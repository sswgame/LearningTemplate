/**
 * @file CommentFold.ts
 * @brief 주석 접기 범위 제공자 · 토글 · 상태 표시줄 단추 · 접힘 상태 기억을 잇습니다.
 * @details 접기 범위는 `FoldingRangeProvider` 로 `FoldingRangeKind.Comment` 를 내고, 접기 · 펼치기는 VS Code 의 `editor.fold` /
 *          `editor.unfold` 에 주석 범위의 시작 줄만 넘깁니다 — 코드 블록의 접힘 상태는 건드리지 않습니다. VS Code 는 여러 제공자
 *          (C/C++ · clangd)의 범위를 합치므로, 같은 줄에서 시작하는 남의 주석 범위가 이겨도 접히는 것은 그 주석입니다.
 *          그런 확장이 없으면 들여쓰기 코드 범위도 함께 냅니다 — 제공자를 등록하면 VS Code 가 들여쓰기 접기를 끄기 때문입니다.
 *          상용 대조: VS Code 내장 `editor.foldAllBlockComments` 에는 종류 구분 · 토글 · 기억이 없다. JetBrains IDE 는 "처음 열 때 접을 것" 을
 *          종류(파일 머리 · 문서 주석)로 고른다 — 이 기능은 종류별로 토글하며, 토글한 파일은 접은 종류를 기억했다가 그대로 연다.
 */

import * as vscode from 'vscode';

import type { Feature, FeatureInfo } from '../Common/Feature';
import { collectFoldRanges, FoldRange, FoldType, LineRange, scanComments } from './CommentScanner';
import { FoldMemory, kListFoldType, reconcileFoldedTypes, shouldFoldOnToggle } from './FoldState';
import { collectIndentRanges } from './IndentFolding';

/** @brief 작업 영역 저장소에서 파일별 접힘 기억을 두는 키입니다. */
const kMemoryKey = 'commentFold.foldedTypes';
/** @brief C · C++ 코드 접기 범위를 내는 확장입니다. 하나라도 켜져 있으면 들여쓰기 범위를 내지 않습니다(그 확장의 범위가 정확하다). */
const kListCppFoldingExtensionId = ['ms-vscode.cpptools', 'llvm-vs-code-extensions.vscode-clangd'];
const kFoldTypeText: Record<FoldType, string> = { [FoldType.Header]: '파일 머리', [FoldType.Doc]: '문서', [FoldType.Plain]: '그 밖' };

/** @brief 설정 `commentFold.*` 입니다. 기본값은 package.json 에 있습니다. */
interface Settings { types: FoldType[]; foldOnOpen: boolean; rememberState: boolean; minimumLineCount: number }
/** @brief 문서마다 한 번 읽는 것입니다. `tabSize` 는 코드 범위를 내지 않는 문서면 null 입니다. */
interface DocumentSetup { settings: Settings; tabSize: number | null }
interface RangeEntry { version: number; listRange: FoldRange[]; listCodeRange: LineRange[] }

/**
 * @brief 이 확장이 코드(들여쓰기) 접기 범위도 내야 하는가.
 * @details 접기 제공자를 등록하면 VS Code 는 그 언어의 들여쓰기 접기를 끈다 — 코드 범위를 내는 다른 확장이 없으면 대신 낸다.
 *          C/C++ 확장은 `C_Cpp.codeFolding` 이 `disabled` 이면 범위를 내지 않는다. HLSL 은 아는 제공자가 없어 늘 낸다.
 */
function needsCodeRanges(document: vscode.TextDocument): boolean {
    if (document.languageId === 'hlsl')
        return true;
    const bHasCpptools = vscode.extensions.getExtension(kListCppFoldingExtensionId[0]) !== undefined
        && vscode.workspace.getConfiguration('C_Cpp').get('codeFolding') !== 'disabled';   // 창 범위 설정이라 문서를 주지 않는다(주면 VS Code 가 로그에 경고를 남긴다)
    return !bHasCpptools && vscode.extensions.getExtension(kListCppFoldingExtensionId[1]) === undefined;
}

/** @brief 문서마다 접을 범위 · 설정 · 접힌 종류를 들고, 명령 · 상태 표시줄을 고칩니다. */
export class CommentFold implements Feature, vscode.FoldingRangeProvider {
    /** @brief 파일별 접힘 기억입니다(세션을 넘는다). */
    private readonly _memory: FoldMemory;
    /** @brief 문서 URI → 접을 범위입니다. 토크나이즈는 문서 판이 바뀔 때만 합니다. */
    private _mapRange: Map<string, RangeEntry> = new Map();
    /** @brief 문서 URI → 설정입니다. 설정 · 확장 목록이 바뀔 때까지 문서마다 한 번 읽습니다. */
    private _mapSetup: Map<string, DocumentSetup> = new Map();
    /** @brief 문서 URI → 접힌 종류입니다. 없으면 모두 펴짐입니다. */
    private _mapFoldedType: Map<string, Set<FoldType>> = new Map();
    /** @brief 이미 연 문서입니다(열 때 접기는 처음 볼 때 한 번만). */
    private _uniqueOpened: Set<string> = new Set();
    /** @brief 문맥 키에 마지막으로 넣은 값입니다. */
    private _bSupportedContext: boolean | null = null;
    /** @brief 접기 범위가 바뀌었다고 VS Code 에 알립니다(설정이 바뀔 때). */
    private _rangeChangeEmitter = new vscode.EventEmitter<void>();
    readonly onDidChangeFoldingRanges = this._rangeChangeEmitter.event;
    /** @brief 지금 상태를 보이는 상태 표시줄 단추입니다. 누르면 토글합니다. */
    private _statusItem: vscode.StatusBarItem = vscode.window.createStatusBarItem('commentFold.status', vscode.StatusBarAlignment.Right, 100);

    private readonly _listDisposable: vscode.Disposable[];

    /** @param _memento 파일별 접힘 기억을 두는 작업 영역 저장소(`ExtensionContext.workspaceState`)입니다. */
    constructor(private readonly _info: FeatureInfo, private readonly _memento: vscode.Memento) {
        this._memory = new FoldMemory(_memento.get(kMemoryKey));
        this._statusItem.name = _info.displayName;
        this._statusItem.command = `${_info.prefix}.toggle`;
        this._listDisposable = [
            this._statusItem,
            this._rangeChangeEmitter,
            vscode.languages.registerFoldingRangeProvider(_info.listLanguage.map((language) => ({ language })), this),
            vscode.window.onDidChangeActiveTextEditor((editor) => this.handleActiveEditor(editor)),
            vscode.window.onDidChangeTextEditorVisibleRanges((event) => this.handleVisibleRanges(event.textEditor)),
            vscode.workspace.onDidCloseTextDocument((document) => this.forgetDocument(document)),
            vscode.workspace.onDidChangeConfiguration((event) => this.handleConfigurationChange(event)),
            vscode.extensions.onDidChange(() => this.invalidate()),
        ];
        void this.handleActiveEditor(vscode.window.activeTextEditor);
    }

    dispose(): void {
        this._listDisposable.forEach((disposable) => disposable.dispose());
        this._setSupportedContext(false);
    }

    /** @brief 문서가 다루는 언어인가. */
    isSupported(document: vscode.TextDocument): boolean {
        return this._info.listLanguage.includes(document.languageId);
    }

    getSettings(document: vscode.TextDocument): Settings {
        return this._getSetup(document).settings;
    }

    /** @brief 주석 접을 범위입니다. */
    getFoldRanges(document: vscode.TextDocument): FoldRange[] {
        return this._getRangeEntry(document).listRange;
    }

    /** @brief 문서에서 접혀 있다고 아는 종류의 사본입니다. */
    getFoldedTypes(document: vscode.TextDocument): Set<FoldType> {
        return new Set(this._mapFoldedType.get(document.uri.toString()));
    }

    /** @brief `FoldingRangeProvider` 입니다 — 주석 범위와, 필요하면 들여쓰기 코드 범위입니다. */
    provideFoldingRanges(document: vscode.TextDocument): vscode.FoldingRange[] {
        const entry = this._getRangeEntry(document);
        return entry.listRange.map((range) => new vscode.FoldingRange(range.start, range.end, vscode.FoldingRangeKind.Comment))
            .concat(entry.listCodeRange.map((range) => new vscode.FoldingRange(range.start, range.end)));
    }

    /** @brief 활성 편집기에서 종류들을 토글합니다. 종류를 주지 않으면 설정 `commentFold.types` 의 것입니다. 방향은 화면으로 바로잡은 상태가 정합니다(`shouldFoldOnToggle`). */
    async toggle(listToggleType?: readonly FoldType[]): Promise<void> {
        const editor = vscode.window.activeTextEditor;
        if (editor === undefined || !this.isSupported(editor.document))
            return;
        const uniquePresentType = this._getPresentTypes(editor.document);
        const listType = (listToggleType ?? this._getTargetTypes(editor.document)).filter((type) => uniquePresentType.has(type));
        // `editor.fold` 는 포커스가 있는 코드 편집기에 가고, 채팅 · 디버그 콘솔의 입력 칸도 코드 편집기다 — 활성 편집기로 포커스를 옮긴다.
        // diff 는 옮기면 늘 오른쪽으로 가므로 그대로 둔다. 열 때 저절로 접는 길은 포커스를 뺏지 않는다(탐색기에서 미리 보는 중일 수 있다).
        const activeTab = vscode.window.tabGroups.activeTabGroup.activeTab;
        if (activeTab === undefined || (activeTab.input instanceof vscode.TabInputTextDiff) === false)
            await vscode.commands.executeCommand('workbench.action.focusActiveEditorGroup');
        await this.setTypesFolded(editor, listType, shouldFoldOnToggle(listType, this._reconcile(editor)), true);
    }

    /**
     * @brief 편집기에서 @p listType 종류의 주석을 모두 접거나(bFold) 폅니다. `editor.fold` 는 활성 편집기에 하므로 먼저 활성으로 만듭니다.
     * @details 그 종류의 주석이 문서에 없으면 아무것도 하지 않습니다(없는 것을 "접힘" 으로 적지 않는다).
     * @param bRemember 파일별 기억에 쓸지입니다. 사용자가 토글한 것만 true 입니다 — 열 때 저절로 접은 것을 쓰면 그 뒤의 설정 변경이 그 파일에 듣지 않습니다.
     */
    async setTypesFolded(editor: vscode.TextEditor, listType: readonly FoldType[], bFold: boolean, bRemember: boolean): Promise<void> {
        const listLine = this.getFoldRanges(editor.document).filter((range) => listType.includes(range.type)).map((range) => range.start);
        if (listLine.length === 0)
            return;
        if (vscode.window.activeTextEditor !== editor)
            await vscode.window.showTextDocument(editor.document, editor.viewColumn);
        // levels 1 · direction down: 시작 줄을 품은 가장 안쪽 범위(그 주석) 하나만 — 바깥 코드 블록과 안쪽 범위는 그대로 둔다.
        await vscode.commands.executeCommand(bFold ? 'editor.fold' : 'editor.unfold', { levels: 1, direction: 'down', selectionLines: listLine });
        const uniquePresentType = this._getPresentTypes(editor.document);
        const uniqueFoldedType = this.getFoldedTypes(editor.document);
        for (const type of listType) {
            if (bFold && uniquePresentType.has(type))
                uniqueFoldedType.add(type);
            else
                uniqueFoldedType.delete(type);
        }
        this._setFoldedTypes(editor.document, uniqueFoldedType, bRemember);
    }

    /** @brief 편집기가 활성이 되면: 처음 보는 문서는 기억한 대로(없으면 `foldOnOpen` 대로) 접고, 상태 표시줄을 고칩니다. */
    async handleActiveEditor(editor: vscode.TextEditor | undefined): Promise<void> {
        this.refreshStatus();
        if (editor === undefined || !this.isSupported(editor.document))
            return;
        const key = editor.document.uri.toString();
        if (this._uniqueOpened.has(key))
            return;
        this._uniqueOpened.add(key);
        const settings = this.getSettings(editor.document);
        const uniqueRememberedType = this._isRemembered(editor.document) ? this._memory.find(key) : undefined;
        let listType: FoldType[] = [];
        if (uniqueRememberedType !== undefined)
            listType = Array.from(uniqueRememberedType);
        else if (settings.foldOnOpen)
            listType = this._getTargetTypes(editor.document);
        if (listType.length > 0)
            await this.setTypesFolded(editor, listType, true, false);
    }

    /** @brief 편집기의 보이는 줄이 바뀌면(스크롤 · 손으로 접고 펴기) 아는 상태를 화면에 맞춰 고칩니다. 기억 파일에는 쓰지 않습니다. */
    handleVisibleRanges(editor: vscode.TextEditor): void {
        if (!this.isSupported(editor.document))
            return;
        const uniqueKnownType = this.getFoldedTypes(editor.document);
        const uniqueSeenType = this._reconcile(editor);
        if (kListFoldType.some((type) => uniqueKnownType.has(type) !== uniqueSeenType.has(type)))
            this._setFoldedTypes(editor.document, uniqueSeenType, false);
    }

    /** @brief 문서를 닫으면 캐시 · 이 창의 상태를 지웁니다(파일별 기억은 남는다). */
    forgetDocument(document: vscode.TextDocument): void {
        const key = document.uri.toString();
        this._mapRange.delete(key);
        this._mapSetup.delete(key);
        this._mapFoldedType.delete(key);
        this._uniqueOpened.delete(key);
    }

    /** @brief 설정 · 확장 목록이 바뀌면 캐시를 버리고 범위를 다시 받게 합니다. */
    handleConfigurationChange(event: vscode.ConfigurationChangeEvent): void {
        if ([this._info.prefix, 'editor.tabSize', 'C_Cpp.codeFolding'].some((section) => event.affectsConfiguration(section)))
            this.invalidate();
    }

    /** @brief 문서마다 읽어 둔 설정 · 범위를 버립니다. */
    invalidate(): void {
        this._mapRange.clear();
        this._mapSetup.clear();
        this._rangeChangeEmitter.fire();
        this.refreshStatus();
    }

    /** @brief 상태 표시줄 단추와 문맥 키를 활성 편집기 상태로 고칩니다. 다루지 않는 언어면 단추를 숨깁니다. */
    refreshStatus(): void {
        const editor = vscode.window.activeTextEditor;
        if (editor === undefined || !this.isSupported(editor.document)) {
            this._setSupportedContext(false);
            this._statusItem.hide();
            return;
        }
        this._setSupportedContext(true);
        // 문서에 있는 종류만 견준다 — 문서 주석이 없는 파일에서 "문서 주석이 안 접혔다" 고 하지 않는다.
        const uniquePresentType = this._getPresentTypes(editor.document);
        const uniqueFoldedType = this.getFoldedTypes(editor.document);
        const listFoldedType = kListFoldType.filter((type) => uniqueFoldedType.has(type) && uniquePresentType.has(type));
        const listTargetType = this._getTargetTypes(editor.document).filter((type) => uniquePresentType.has(type));
        const bExactlyTarget = listFoldedType.length === listTargetType.length && listTargetType.every((type) => uniqueFoldedType.has(type));
        const makeText = (listType: readonly FoldType[]): string => listType.map((type) => kFoldTypeText[type]).join(' · ');
        if (listFoldedType.length === 0) {
            this._statusItem.text = '$(unfold) 주석';
            this._statusItem.tooltip = '주석이 펴져 있습니다 — 누르면 접습니다';
        } else {
            // 토글 대상과 다르게 접혀 있으면(종류별 명령 · 손으로 접음) 무엇이 접혀 있는지 적는다.
            this._statusItem.text = bExactlyTarget ? '$(fold) 주석' : `$(fold) 주석: ${makeText(listFoldedType)}`;
            // 접힌 것이 토글 대상이 아니면 누를 때 펴지지 않는다 — 대상 종류가 접히고, 대상이 문서에 없으면 아무 일도 없다.
            let clickText = ' — 누르면 폅니다';
            if (shouldFoldOnToggle(listTargetType, uniqueFoldedType))
                clickText = listTargetType.length === 0 ? '' : ` — 누르면 ${makeText(listTargetType)} 주석을 접습니다`;
            this._statusItem.tooltip = `접힌 주석: ${makeText(listFoldedType)}${clickText}`;
        }
        this._statusItem.show();
    }

    private _setSupportedContext(bSupported: boolean): void {
        if (this._bSupportedContext === bSupported)
            return;
        this._bSupportedContext = bSupported;
        void vscode.commands.executeCommand('setContext', this._info.when!, bSupported);
    }

    /** @brief 토글 대상 종류입니다 — 설정 `commentFold.types` 에서 아는 종류만, 정해진 순서로. */
    private _getTargetTypes(document: vscode.TextDocument): FoldType[] {
        const listConfigured = this.getSettings(document).types;
        return kListFoldType.filter((type) => listConfigured.includes(type));
    }

    /** @brief 문서에 접을 범위가 있는 종류입니다. */
    private _getPresentTypes(document: vscode.TextDocument): Set<FoldType> {
        return new Set(this.getFoldRanges(document).map((range) => range.type));
    }

    /** @brief 아는 접힘 상태를 편집기에 보이는 줄로 바로잡은 것입니다. */
    private _reconcile(editor: vscode.TextEditor): Set<FoldType> {
        const listVisibleRange = editor.visibleRanges.map((range) => ({ start: range.start.line, end: range.end.line }));
        return reconcileFoldedTypes(this.getFoldRanges(editor.document), this.getFoldedTypes(editor.document), listVisibleRange);
    }

    /** @brief 문서의 접힌 종류를 적고 상태 표시줄을 고칩니다. @p bRemember 이고 설정이 켜져 있으면 파일별 기억에도 씁니다. */
    private _setFoldedTypes(document: vscode.TextDocument, uniqueFoldedType: Set<FoldType>, bRemember: boolean): void {
        const key = document.uri.toString();
        this._mapFoldedType.set(key, uniqueFoldedType);
        if (bRemember && this._isRemembered(document)) {
            this._memory.remember(key, uniqueFoldedType);
            void this._memento.update(kMemoryKey, this._memory.toJson());
        }
        this.refreshStatus();
    }

    /** @brief 이 문서의 접힘을 파일별 기억에 두는가 — 설정이 켜져 있고 이름이 있는 문서일 때입니다(제목 없는 문서의 이름은 다른 글에 다시 쓰인다). */
    private _isRemembered(document: vscode.TextDocument): boolean {
        return !document.isUntitled && this.getSettings(document).rememberState;
    }

    /** @brief 문서의 설정과 거기서 나오는 값입니다. 설정 API 는 문서 판마다가 아니라 문서마다 한 번 부릅니다. */
    private _getSetup(document: vscode.TextDocument): DocumentSetup {
        const key = document.uri.toString();
        const cached = this._mapSetup.get(key);
        if (cached !== undefined)
            return cached;
        // package.json 의 `commentFold.*` 를 모두 가진 객체다
        const settings = vscode.workspace.getConfiguration(undefined, document).get<Settings>(this._info.prefix)!;
        const setup = { settings, tabSize: needsCodeRanges(document) ? vscode.workspace.getConfiguration('editor', document).get<number>('tabSize')! : null };
        this._mapSetup.set(key, setup);
        return setup;
    }

    /** @brief 문서 판의 범위 캐시 항목입니다. 판이 바뀌었으면 다시 셉니다. */
    private _getRangeEntry(document: vscode.TextDocument): RangeEntry {
        const key = document.uri.toString();
        const cached = this._mapRange.get(key);
        if (cached !== undefined && cached.version === document.version)
            return cached;
        const setup = this._getSetup(document);
        const text = document.getText();
        const listRange = collectFoldRanges(scanComments(text), setup.settings.minimumLineCount);
        let listCodeRange: LineRange[] = [];
        if (setup.tabSize !== null) {
            // 같은 줄에서 시작하는 범위는 VS Code 가 하나만 남긴다 — 주석 범위가 남게 코드 범위 쪽을 뺀다.
            const uniqueCommentStart = new Set(listRange.map((range) => range.start));
            listCodeRange = collectIndentRanges(text, setup.tabSize).filter((range) => !uniqueCommentStart.has(range.start));
        }
        const entry = { version: document.version, listRange, listCodeRange };
        this._mapRange.set(key, entry);
        return entry;
    }
}

export function activate(context: vscode.ExtensionContext, info: FeatureInfo): CommentFold {
    return new CommentFold(info, context.workspaceState);
}
